#include "DesktopShell.h"
#include "FinderEvents.h"
#include "build-id.h"
#include "Viewer.h"
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <cstdio>

int main(int argc, char **argv) {
  if (argc == 3 && QByteArray(argv[1]) == "--mcp") {
    QCoreApplication service(argc, argv);
    return AgentBridge::stdio(QString::fromLocal8Bit(argv[2]));
  }
  if (argc == 2 && QByteArray(argv[1]) == "--version") {
    printf("Zephpane %s / Qt %s\n", zeph::buildId(), qVersion());
    return 0;
  }
  QGuiApplication app(argc, argv);
  app.setApplicationName("Zephpane");
  Viewer viewer;
  FinderEvents events(viewer);
  DesktopShell shell(viewer);
  QQmlApplicationEngine engine;
  engine.setInitialProperties({{"session", QVariant::fromValue(&viewer)},
                               {"shell", QVariant::fromValue(&shell)}});
  engine.load(QUrl("qrc:/ui/Main.qml"));
  if (engine.rootObjects().isEmpty())
    return 2;
  if (app.arguments().contains("--smoke"))
    QTimer::singleShot(300, &app, &QCoreApplication::quit);
  else
    shell.attach(qobject_cast<QWindow *>(engine.rootObjects().first()));
  return app.exec();
}
