#include "DesktopShell.h"
#include "Viewer.h"
#include <QFileOpenEvent>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <cstdio>
class Application : public QGuiApplication {
public:
  using QGuiApplication::QGuiApplication;
  QPointer<Viewer> model;
  bool event(QEvent *event) override {
    if (event->type() != QEvent::FileOpen)
      return QGuiApplication::event(event);
    const QUrl url = static_cast<QFileOpenEvent *>(event)->url();
    if (!url.isLocalFile() || !url.host().isEmpty() || url.hasQuery() ||
        url.hasFragment())
      return false;
    auto file = url.toLocalFile();
    QTimer::singleShot(0, this, [this, file] {
      if (model)
        model->requestShortcut(file);
    });
    return true;
  }
};

int main(int argc, char **argv) {
  if (argc == 3 && QByteArray(argv[1]) == "--mcp") {
    QCoreApplication service(argc, argv);
    return AgentBridge::stdio(QString::fromLocal8Bit(argv[2]));
  }
  if (argc == 2 && QByteArray(argv[1]) == "--version") {
    printf("Zephpane %s / Qt %s\n", ZP_BUILD, qVersion());
    return 0;
  }
  Application app(argc, argv);
  app.setApplicationName("Zephpane");
  Viewer viewer;
  app.model = &viewer;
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
