#pragma once
#include "../../endpoints/ui/ServiceProfile.h"
#include <QAccessible>
#include <QGuiApplication>
#include <QImage>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QtTest>

// Exercise the same form in both roles. No sign-in or external server.
inline void checkServiceLogin(QQuickItem *form, bool host) {
  using namespace zeph::fields;
  const QString pin(43, 'A');
  QVERIFY(
      login("https://example.invalid", pin, "Alpha", "secret", "direct", {}));
  QVERIFY(
      login("http://127.0.0.1:59999", pin, "ab-12", "secret", "auto", "one"));
  QVERIFY(login("http://[::1]:59999", pin, "ab.cd", "secret", "relay", "two"));
  for (const auto *bad :
       {"https://name@example.invalid", "https://domain/path",
        "https://domain/", "http://example.invalid", "https://domain?q",
        "https://domain#text", "https://example.invalid:443",
        "http://127.0.0.12:3001"})
    QVERIFY(!endpoint(bad));
  for (const auto *bad : {"a", "x y", "OIDC-account", "name\n", "user@host"})
    QVERIFY(
        !login("https://example.invalid", pin, bad, "secret", "direct", {}));
  QVERIFY(
      !login("https://example.invalid", pin, "name", "secret", "relay", {}));
  QVERIFY(!login("https://example.invalid", pin, "name", "secret", "auto",
                 "one/two"));
  QVERIFY(!token(QString(43, 'B'), 32));
  const QString address = "https://example.invalid:58443";
  const auto link = share(address, pin, "auto", "home");
  QVERIFY(!link.isEmpty());
  QCOMPARE(serverLink(link)["origin"].toString(), address);
  QCOMPARE(serverLink(link)["mode"].toString(), "auto");
  QVERIFY(serverLink(link + "&password=secret").isEmpty());
  QVERIFY(serverLink(link + "&pin=" + pin).isEmpty());
  QVERIFY(serverLink(link + "#ref").isEmpty());
  QVERIFY(share("http://example.invalid", pin, "auto", {}).isEmpty());
  zeph::ServiceLogin attempt, restored;
  attempt.profile = {address, pin, "tester", "auto", "home", false, true, true};
  attempt.generate();
  QVERIFY(!attempt.saved() && attempt.pack().isEmpty());
  QVERIFY(attempt.verified({{"device", QString(24, 'A')}, {"loginUntil", 123456}}));
  QVERIFY(attempt.saved());
  QVERIFY(!attempt.verified({{"device", QString(24, 'B')}, {"loginUntil", 123456}}));
  QVERIFY(!attempt.verified({{"device", QString(24, 'A')}, {"loginUntil", 123457}}));
  QVERIFY(restored.unpack(attempt.pack()));
  QVERIFY(restored.profile == attempt.profile && restored.saved() &&
          restored.receipt == attempt.receipt);
  QVERIFY(!QJsonDocument::fromVariant(attempt.profile.form()).toJson().contains(attempt.receipt));
  QVERIFY(!link.contains(attempt.receipt) && !link.contains("tester"));
  auto bad = QJsonDocument::fromJson(attempt.pack()).object();
  bad["password"] = "never";
  QVERIFY(!restored.unpack(QJsonDocument(bad).toJson()));
  QVERIFY(restored.receipt.isEmpty() && !restored.saved());
  attempt.wipe();
  QVERIFY(restored.unpack(attempt.pack()) && !restored.saved());
  QVERIFY(!restored.unpack(QByteArray(4097, 'x')));
  QVERIFY(form);
  QTRY_VERIFY(form->isVisible());
  auto field = [form](const char *name) {
    return form->findChild<QQuickItem *>(name);
  };
  auto *submit = field("serverSubmit"), *secret = field("serverSecret");
  auto *node = field("serverNode"), *rights = field("serverRights");
  QVERIFY(submit && secret && node && rights);
  QVERIFY(field("rememberLogin") && form->property("keep").toBool());
  QVERIFY(!field("resumeLogin")->isVisible());
  QVERIFY(!field("automaticService")->isVisible() && !rights->isVisible());
  QVERIFY(form->property("automatic").toBool());
  form->setProperty("advanced", true);
  QCOMPARE(field("automaticService")->isVisible(), host);
  form->setProperty("keep", false);
  QCOMPARE(rights->isVisible(), !host);
  form->setProperty("advanced", false);
  QVERIFY(!rights->isVisible());
  QVERIFY(secret->property("echoMode").toInt() != 0);
  QVERIFY(secret->property("inputMethodHints").toInt() & Qt::ImhSensitiveData);
  QVERIFY(!submit->isEnabled() && !node->isVisible());
  for (const auto *id : {"serverUrl", "serverPin", "serverLogin"})
    QVERIFY(field(id));
  auto *server = field("serverUrl");
  QVERIFY(server->isVisible() && !field("serverPin")->isVisible());
  server->setProperty("text", link);
  QVERIFY(QMetaObject::invokeMethod(server, "textEdited"));
  QTRY_VERIFY(form->property("collapsed").toBool());
  QCOMPARE(server->property("text").toString(), address);
  QCOMPARE(field("serverPin")->property("text").toString(), pin);
  QVERIFY(!form->property("keep").toBool() && !submit->isEnabled());
  QVERIFY(QMetaObject::invokeMethod(field("editServer"), "click"));
  server->setProperty("text", "https://example.invalid");
  QVERIFY(QMetaObject::invokeMethod(server, "textEdited"));
  QTRY_VERIFY(field("serverPin")->isVisible());
  QVERIFY(field("serverPin")->property("text").toString().isEmpty());
  field("serverLogin")->setProperty("text", "test");
  field("serverPin")->setProperty("text", QString(43, 'A'));
  QVERIFY(!submit->isEnabled());
  secret->setProperty("text", "fixture");
  QTRY_VERIFY(submit->isEnabled());
  form->setProperty("mode", "relay");
  QTRY_VERIFY(node->isVisible() && !submit->isEnabled());
  node->setProperty("text", "test");
  QTRY_VERIFY(submit->isEnabled());
  form->setProperty("mode", "direct");
  QTRY_VERIFY(!node->isVisible());
}

// Use the offscreen QPA. Send events only to this fixture window, without
// positioning the desktop pointer or requiring a screen capture.
inline void checkWorkspaceNavigation(QQuickWindow *window) {
  QCOMPARE(QGuiApplication::platformName(), QString("offscreen"));
  QVERIFY(window);
  QTRY_VERIFY(window->isExposed());
  auto nav = [&](int slot) {
    return window->findChild<QQuickItem *>("nav" + QString::number(slot));
  };
  auto point = [](QQuickItem *button) {
    return button->mapToScene(button->boundingRect().center()).toPoint();
  };
  auto hover = [window](QPointF p) {
    QMouseEvent move(QEvent::MouseMove, p, p, window->mapToGlobal(p),
                     Qt::NoButton, {}, {});
    QCoreApplication::sendEvent(window, &move);
  };
  QCOMPARE(window->property("section").toInt(), 0);
  QVERIFY2(!nav(5), "Access belongs under Settings");
  for (int page : {1, 3}) {
    auto *button = nav(page);
    QVERIFY(button);
    QTRY_VERIFY(button->isVisible() && button->width() > 60);
    auto *bg = button->property("background").value<QQuickItem *>();
    QVERIFY(bg);
    hover(point(button));
    QTRY_VERIFY(button->property("hoverActive").toBool());
    QTRY_VERIFY(bg->property("color").value<QColor>().alpha() > 0);
    QTest::qWait(150);
    auto shade = bg->property("color");
    // The old tooltip appeared after 550 ms. Ensure state and color hold
    // while the window receives ordinary UI updates without further motion.
    for (int i = 0; i < 8; ++i) {
      window->update();
      QTest::qWait(85);
      QVERIFY(button->property("hoverActive").toBool());
      QCOMPARE(bg->property("color"), shade);
    }
    hover({window->width() - 30., 40.});
    QTRY_VERIFY(!button->property("hoverActive").toBool());
    QTRY_COMPARE(bg->property("color").value<QColor>().alpha(), 0);
  }
  for (int width : {812, 1036}) {
    window->resize(width, 555);
    QTRY_COMPARE(window->property("compact").toBool(), width == 812);
    int last = 0;
    for (int page : {0, 6, 1, 4, 2, 7, 3}) {
      auto *button = nav(page);
      QVERIFY(button);
      QTRY_COMPARE(button->property("text").toString().isEmpty(), width == 812);
      QTRY_VERIFY(button->width() >= 35 && button->height() >= 30);
      QVERIFY(!button->property("hint").toString().isEmpty());
      auto p = point(button);
      QVERIFY(p.y() >= last + 35 && p.y() < window->height());
      last = p.y();
      QTest::mouseClick(window, Qt::LeftButton, {}, p);
      QTRY_COMPARE(window->property("section").toInt(), page);
      QTRY_VERIFY(button->property("selected").toBool());
    }
  }
  for (const auto &[key, page] : std::initializer_list<std::pair<Qt::Key, int>>{
           {Qt::Key_3, 4}, {Qt::Key_4, 2}, {Qt::Key_5, 3}}) {
    QTest::keyClick(window, key, Qt::ControlModifier);
    QTRY_COMPARE(window->property("section").toInt(), page);
  }
  // The palette and the navigation pane share shortcut keys. A command
  // being edited must not silently change the page underneath it.
  auto *palette = window->findChild<QQuickItem *>("paletteButton");
  auto *query = window->findChild<QQuickItem *>("paletteQuery");
  QVERIFY(palette && query);
  QTest::mouseClick(window, Qt::LeftButton, {}, point(palette));
  QTRY_VERIFY(query->hasActiveFocus());
  QTest::keyClick(window, Qt::Key_1, Qt::ControlModifier);
  QCOMPARE(window->property("section").toInt(), 3);
  QVERIFY(query->hasActiveFocus());
  QTest::keyClick(window, Qt::Key_Escape);
  QTRY_VERIFY(!query->isVisible());
  QTest::keyClick(window, Qt::Key_1, Qt::ControlModifier);
  QTRY_COMPARE(window->property("section").toInt(), 0);
  auto *toggle = window->findChild<QQuickItem *>("sidebarToggle");
  QVERIFY(toggle && toggle->isEnabled());
  QTest::mouseClick(window, Qt::LeftButton, {}, point(toggle));
  QTRY_VERIFY(window->property("compact").toBool());
  auto *settings = nav(3);
  QTRY_VERIFY(settings->width() < 60);
  auto *bg = settings->property("background").value<QQuickItem *>();
  QVERIFY(bg);
  hover(point(settings));
  QTRY_VERIFY(settings->property("hoverActive").toBool());
  QTest::qWait(160);
  const auto shade = bg->property("color");
  QVERIFY(shade.value<QColor>().alpha() > 0);
  // Hints are enabled only with the sidebar collapsed.
  for (int i = 0; i < 8; ++i) {
    window->update();
    QTest::qWait(90);
    QVERIFY(settings->property("hoverActive").toBool());
    QCOMPARE(bg->property("color"), shade);
  }
  hover(point(toggle));
  QTRY_VERIFY(!settings->property("hoverActive").toBool());
  QTest::mouseClick(window, Qt::LeftButton, {}, point(toggle));
  QTRY_VERIFY(!window->property("compact").toBool());
  QTRY_VERIFY(settings->width() > 60);
}

// Explicit opt-in only, and only this single QtTest function. The native run
// creates a disposable workspace, uses the app's own scene graph readback,
// and never reads pixels from another app or changes the system cursor.
inline bool nativeHoverRun() {
  const auto args = QCoreApplication::arguments();
  return qEnvironmentVariable("ZP_TEST_HOVER_NATIVE") == "1" &&
         args.size() == 2 && args[1] == "navigation" &&
         (QGuiApplication::platformName() == "cocoa" ||
          QGuiApplication::platformName() == "windows");
}

// Check the transition too. A correctly held end colour can still have a
// dark intermediate frame if the fill animates from transparent black.
inline void checkHoverTransition(QQuickWindow *window, QQuickItem *button,
                                 const QString &theme, bool pixels = false) {
  QVERIFY(button && !button->property("selected").toBool());
  auto *bg = button->property("background").value<QQuickItem *>();
  auto *design = button->property("d").value<QObject *>();
  QVERIFY(bg && design);
  const auto target = design->property("hoverColor").value<QColor>();
  QVERIFY(target.isValid());
  const auto inside = button->mapToScene(button->boundingRect().center());
  const QPointF outside(window->width() - 35., 45.);
  auto hover = [window](QPointF p) {
    QMouseEvent move(QEvent::MouseMove, p, p, window->mapToGlobal(p),
                     Qt::NoButton, {}, {});
    QCoreApplication::sendEvent(window, &move);
  };
  hover(outside);
  QTRY_COMPARE(bg->property("color").value<QColor>().alpha(), 0);
  // In pixel runs, also sample the composited surface. Use
  // the clear strip between the focus border and the first glyph. Never
  // grab the host desktop or save an image.
  auto pixel = [window, button]() -> QColor {
    const QImage image = window->grabWindow();
    if (image.isNull())
      return {};
    const auto p = button->mapToScene({6., button->height() / 2.});
    return image.pixelColor(qRound(p.x() * image.width() / window->width()),
                            qRound(p.y() * image.height() / window->height()));
  };
  QColor idle;
  int frames = 0, middle = 0, excursion = 0;
  if (pixels) {
    if (nativeHoverRun()) {
      QTRY_VERIFY(window->isExposed());
      const auto api = window->rendererInterface()->graphicsApi();
      qInfo() << "hover renderer" << api << "DPR" << window->devicePixelRatio();
      QVERIFY(api == QSGRendererInterface::Metal ||
              api == QSGRendererInterface::Direct3D11 ||
              api == QSGRendererInterface::Direct3D12);
    } else {
      QCOMPARE(QGuiApplication::platformName(), QString("offscreen"));
      QCOMPARE(qgetenv("QT_QUICK_BACKEND"), QByteArray("software"));
    }
    QTest::qWait(45);
    idle = pixel();
    QVERIFY(idle.isValid() && idle != target);
  }
  int samples = 0;
  for (int phase = 0; phase < 4; ++phase) {
    const bool enter = !(phase % 2), full = phase < 2;
    int previous = bg->property("color").value<QColor>().alpha();
    hover(enter ? inside : outside);
    QElapsedTimer timer;
    timer.start();
    do {
      QTest::qWait(4);
      const auto color = bg->property("color").value<QColor>();
      const auto a = color.alpha();
      QCOMPARE(button->property("hoverActive").toBool(), enter);
      QVERIFY(enter ? a >= previous : a <= previous);
      if (a > 0) {
        const auto detail = QString("%1 %2 alpha %3 RGB %4 expected %5")
                                .arg(theme, button->objectName())
                                .arg(a).arg(color.name(), target.name());
        QVERIFY2(qAbs(color.red() - target.red()) <= 1 &&
                     qAbs(color.green() - target.green()) <= 1 &&
                     qAbs(color.blue() - target.blue()) <= 1,
                 qPrintable(detail));
        if (a < 255)
          ++samples;
      }
      if (pixels) {
        const QColor current = pixel();
        QVERIFY(current.isValid());
        ++frames;
        if (current != idle && current != target)
          ++middle;
        auto outsideRange = [](int c, int x, int y) {
          return qMax(qMin(x, y) - c, c - qMax(x, y));
        };
        for (auto channel : {&QColor::red, &QColor::green, &QColor::blue})
          excursion = qMax(excursion,
                           outsideRange((current.*channel)(), (idle.*channel)(),
                                        (target.*channel)()));
        const auto detail =
            QString("%1 %2 phase %3 %4 -> %5 -> %6")
                .arg(theme, button->objectName())
                .arg(phase)
                .arg(idle.name(), current.name(), target.name());
        // Allow rounding during premultiplication and composition.
        QVERIFY2(excursion <= 2, qPrintable(detail));
      }
      previous = a;
    } while (timer.elapsed() < (full ? 155 : 31));
    if (full && enter)
      QTRY_COMPARE(bg->property("color").value<QColor>(), target);
    if (full && !enter)
      QTRY_COMPARE(bg->property("color").value<QColor>().alpha(), 0);
    if (pixels && full)
      QTRY_COMPARE(pixel(), enter ? target : idle);
  }
  if (pixels) {
    if (!design->property("reduce").toBool())
      QVERIFY2(middle > 0, "no rendered intermediate colour observed");
    qInfo() << "hover pixels" << theme << window->width()
            << button->objectName() << idle.name() << target.name() << frames
            << middle << excursion;
  }
  QTRY_COMPARE(bg->property("color").value<QColor>().alpha(), 0);
  if (pixels && button->objectName() == "nav4") {
    // Enter from a sibling, traverse icon and text, and leave through the
    // opposite edge. A fresh event over a child must not restart the fill.
    const auto sibling = [&](int slot) {
      return window->findChild<QQuickItem *>("nav" + QString::number(slot));
    };
    QVERIFY(sibling(1) && sibling(2));
    for (int pass = 0; pass < 2; ++pass) {
      auto *from = sibling(1 + pass);
      hover(from->mapToScene(from->boundingRect().center()));
      QTRY_VERIFY(from->property("hoverActive").toBool());
      QTRY_COMPARE(bg->property("color").value<QColor>().alpha(), 0);
      int previous = 0;
      for (int step = 0; step <= 16; ++step) {
        const double fraction = (pass ? 16 - step : step) / 16.;
        hover(button->mapToScene({5. + fraction * (button->width() - 10.),
                                  2. + fraction * (button->height() - 4.)}));
        QTest::qWait(10);
        QVERIFY(button->property("hoverActive").toBool());
        auto a = bg->property("color").value<QColor>().alpha();
        QVERIFY(a >= previous);
        previous = a;
        auto fill = pixel();
        QVERIFY(fill.isValid());
        for (auto c : {&QColor::red, &QColor::green, &QColor::blue}) {
          auto value = (fill.*c)();
          QVERIFY(value >= qMin((idle.*c)(), (target.*c)()) - 2 &&
                  value <= qMax((idle.*c)(), (target.*c)()) + 2);
        }
      }
      QTRY_COMPARE(pixel(), target);
      QTest::qWait(660);
      QVERIFY(button->property("hoverActive").toBool());
      QCOMPARE(pixel(), target);
    }
    hover(outside);
    QTRY_COMPARE(pixel(), idle);
    qInfo() << "hover sweep" << theme << window->width() << "samples" << 34;
  }
  qInfo() << "hover transition" << theme << window->width()
          << button->objectName() << samples << "intermediate samples";
}

template <typename Set>
void checkWorkspaceSizes(QQuickWindow *window, Set pref) {
  auto item = [window](const QString &key) {
    return window->findChild<QQuickItem *>(key);
  };
  auto rect = [](QQuickItem *i) {
    return i->mapRectToScene(i->boundingRect());
  };
  auto *bar = item("workspaceSidebar"), *brand = item("brandRow"),
       *heading = item("sectionHeading"), *status = item("workspaceStatus"),
       *toggle = item("sidebarToggle"), *search = item("paletteButton");
  QVERIFY(bar && brand && heading && status && toggle && search);
  int checked = 0;
  for (auto language : {"zh-Hans", "en", "zh-Hant"}) {
    pref("language", language);
    for (auto theme : {"light", "dark", "system"}) {
      pref("theme", theme);
      for (int width : {812, 919, 920, 1036}) {
        const bool compact = width < 920;
        window->resize(width, 555);
        QTRY_COMPARE(window->property("compact").toBool(), compact);
        QTRY_COMPARE(toggle->isEnabled(), !compact);
        QTRY_VERIFY((bar->width() < 80) == compact);
        auto geometry = [&]() {
          QString report;
          QDebug(&report) << language << theme << "expected" << width << "actual"
                          << window->size() << window->devicePixelRatio()
                          << "sidebar" << rect(bar) << "brand" << rect(brand)
                          << "toggle" << rect(toggle);
          return report;
        };
        QTRY_VERIFY2(rect(bar).contains(rect(brand)), qPrintable(geometry()));
        QTRY_VERIFY2(rect(bar).contains(rect(toggle)), qPrintable(geometry()));
        if (QString(language) == "zh-Hans" && (width == 812 || width == 1036)) {
          const bool pixels =
              (nativeHoverRun() || qEnvironmentVariableIntValue("ZP_TEST_HOVER_PIXELS") == 1) &&
              QString(theme) != "system";
          window->setProperty("section", pixels ? 2 : 0);
          for (int slot : {4, 0, 1, 3}) {
            checkHoverTransition(window, item("nav" + QString::number(slot)),
                                 theme, pixels);
            if (QTest::currentTestFailed())
              return;
            if (!pixels)
              break;
          }
        }
        if (item("dashboard")) {
          QVERIFY(!item("accessPage") && !item("hostPreview"));
        } else {
          window->setProperty("section", 5);
          QTRY_VERIFY(item("nav3")->property("selected").toBool());
          auto *back = item("backToDevices");
          QVERIFY(back && back->isVisible());
          QTRY_VERIFY(!heading->property("truncated").toBool());
          QVERIFY(!heading->property("text").toString().isEmpty());
        }
        ++checked;
        for (int page : {0, 6, 1, 4, 2, 7, 3}) {
          QQuickItem *nav = item("nav" + QString::number(page));
          QVERIFY(nav);
          window->setProperty("section", page);
          QTRY_VERIFY(nav->property("selected").toBool());
          QCoreApplication::processEvents();
          const auto name = nav->property("name").toString();
          const QString context =
              QString("%1 %2 %3 %4").arg(language, theme).arg(width).arg(name);
          QVERIFY2(!name.isEmpty(), qPrintable(context));
          QCOMPARE(heading->property("text").toString(), name);
          auto *ax = QAccessible::queryAccessibleInterface(nav);
          QVERIFY2(ax && ax->text(QAccessible::Name).startsWith(name),
                   qPrintable(context));
          QTRY_VERIFY2(!heading->property("truncated").toBool(),
                       qPrintable(context));
          QTRY_VERIFY2(rect(heading).left() >= rect(bar).right() &&
                           rect(heading).right() <= rect(status).left() &&
                           rect(status).right() <= rect(search).left() &&
                           rect(search).right() <= width,
                       qPrintable(context));
          QVERIFY2(rect(bar).contains(rect(nav)) &&
                       rect(brand).bottom() < rect(nav).top() &&
                       rect(toggle).bottom() < rect(nav).top() &&
                       rect(nav).bottom() < rect(item("profileButton")).top(),
                   qPrintable(context));
          auto *content = nav->property("contentItem").value<QQuickItem *>();
          QVERIFY(content);
          int visibleText = 0;
          for (auto *label : content->findChildren<QQuickItem *>()) {
            if (!label->isVisible() || !label->property("truncated").isValid())
              continue;
            ++visibleText;
            QCOMPARE(label->property("text").toString(), name);
            QTRY_VERIFY2(!label->property("truncated").toBool(),
                         qPrintable(context));
          }
          QCOMPARE(visibleText, int(!compact));
          if (page == 3) {
            auto *tabs = item("settingsTabs");
            QVERIFY(tabs && tabs->isVisible());
            QList<QQuickItem *> cells;
            for (auto *grid : tabs->childItems())
              for (auto *cell : grid->childItems())
                if (cell->objectName().startsWith("settingsTab_"))
                  cells.append(cell);
            QCOMPARE(cells.size(), 8);
            for (auto *cell : cells) {
              QTRY_VERIFY(cell->width() > 40 && qAbs(cell->width() - cells.first()->width()) <= 1);
              QTRY_VERIFY2(rect(tabs).contains(rect(cell)),
                           qPrintable(context + " " + cell->objectName() + " " + geometry()));
              for (auto *label : cell->findChildren<QQuickItem *>())
                if (label->isVisible() && label->property("truncated").isValid())
                  QTRY_VERIFY2(!label->property("truncated").toBool(), qPrintable(context));
            }
          }
          const auto out = qEnvironmentVariable("ZP_CAPTURE_WORKSPACE");
          if (!out.isEmpty() && !nativeHoverRun() && QString(language) == "zh-Hans" &&
              (width == 812 || width == 1036) && QString(theme) != "system" &&
              (page == 0 || page == 3 || page == 6 || page == 7)) {
            QSignalSpy frame(window, &QQuickWindow::frameSwapped);
            window->update();
            QTRY_VERIFY_WITH_TIMEOUT(!frame.isEmpty(), 1600);
            QVERIFY(window->grabWindow().save(out + "/" + QString::number(width)
                       + "-" + theme + "-" + QString::number(page) + ".png"));
          }
          ++checked;
        }
      }
    }
  }
  qInfo() << "workspace sizes, labels and accessible names" << checked;
  QCOMPARE(checked, 288);
  pref("language", "zh-Hans");
  window->setProperty("section", 0);
}
