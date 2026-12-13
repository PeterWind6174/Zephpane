#pragma once
#include "../../endpoints/ui/ServiceFields.h"
#include <QGuiApplication>
#include <QQuickItem>
#include <QQuickWindow>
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
  QVERIFY(form);
  QTRY_VERIFY(form->isVisible());
  auto field = [form](const char *name) {
    return form->findChild<QQuickItem *>(name);
  };
  auto *submit = field("serverSubmit"), *secret = field("serverSecret");
  auto *node = field("serverNode"), *rights = field("serverRights");
  QVERIFY(submit && secret && node && rights);
  QCOMPARE(rights->isVisible(), !host);
  QVERIFY(secret->property("echoMode").toInt() != 0);
  QVERIFY(secret->property("inputMethodHints").toInt() & Qt::ImhSensitiveData);
  QVERIFY(!submit->isEnabled() && !node->isVisible());
  for (const auto *id : {"serverUrl", "serverPin", "serverLogin"})
    QVERIFY(field(id));
  field("serverUrl")->setProperty("text", "https://example.invalid");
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
    for (int page : {0, 5, 1, 2, 4, 3}) {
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
}
