#include "DesktopShell.h"
#include "FinderEvents.h"
#include "build-id.h"
#include "Viewer.h"
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <cstdio>
#include <optional>

int main(int argc, char **argv) {
  if (argc == 3 && QByteArray(argv[1]) == "--mcp") {
    QCoreApplication service(argc, argv);
    return AgentBridge::stdio(QString::fromLocal8Bit(argv[2]));
  }
  if (argc == 2 && QByteArray(argv[1]) == "--version") {
    printf("Zephpane %s / Qt %s\n", zeph::buildId(), qVersion());
    return 0;
  }
  // The packaged binary uses this path even on an already paired Mac.
  bool smoke = false;
  for (int i = 1; i < argc; ++i)
    smoke |= QByteArray(argv[i]) == "--smoke";
  std::optional<QTemporaryDir> profile;
  if (smoke) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QT_QUICK_BACKEND", "software");
    qputenv("QML_DISABLE_DISK_CACHE", "1");
    profile.emplace();
    if (!profile->isValid())
      return 2;
  }
  QGuiApplication app(argc, argv);
  app.setApplicationName("Zephpane");
  Viewer viewer = smoke ? Viewer(*profile) : Viewer();
  std::optional<FinderEvents> events;
  if (!smoke)
    events.emplace(viewer);
  DesktopShell shell(viewer);
  QQmlApplicationEngine engine;
  engine.setInitialProperties({{"session", QVariant::fromValue(&viewer)},
                               {"shell", QVariant::fromValue(&shell)}});
  engine.load(QUrl("qrc:/ui/Main.qml"));
  if (engine.rootObjects().isEmpty())
    return 2;
  if (smoke)
    QTimer::singleShot(300, &app, &QCoreApplication::quit);
  else
    shell.attach(qobject_cast<QWindow *>(engine.rootObjects().first()));
  return app.exec();
}
