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
    printf("Zephpane %s / Qt %s\n", ZP_BUILD, qVersion());
    return 0;
  }
  QGuiApplication app(argc, argv);
  app.setApplicationName("Zephpane");
  Viewer viewer;
  QQmlApplicationEngine engine;
  engine.setInitialProperties({{"session", QVariant::fromValue(&viewer)}});
  engine.load(QUrl("qrc:/ui/Main.qml"));
  if (engine.rootObjects().isEmpty())
    return 2;
  if (app.arguments().contains("--smoke"))
    QTimer::singleShot(300, &app, &QCoreApplication::quit);
  return app.exec();
}
