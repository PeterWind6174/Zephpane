#pragma once
#include "Viewer.h"
#include <QCoreApplication>
#include <QFileOpenEvent>
#include <QPointer>

// Handle only file events addressed to this application. Drop gestures on a
// remote surface are received and scoped by its own window process.
class FinderEvents final : public QObject {
public:
  explicit FinderEvents(Viewer &viewer) : model(&viewer) {
    QCoreApplication::instance()->installEventFilter(this);
  }

private:
  QPointer<Viewer> model;
  bool eventFilter(QObject *receiver, QEvent *event) override {
    if (event->type() != QEvent::FileOpen ||
        receiver != QCoreApplication::instance())
      return false;
    const auto url = static_cast<QFileOpenEvent *>(event)->url();
#ifdef ZP_FIXTURE_BINARY
    if (qEnvironmentVariableIsSet("ZP_TEST_FINDER")) {
      auto path = url.toLocalFile();
      qInfo() << "finder-event" << url.isLocalFile() << "marker"
              << path.endsWith(".zplnk") << "canonical"
              << (QFileInfo(path).canonicalFilePath() == path) << "private"
              << path.startsWith("/private/var/");
    }
#endif
    // Keep invalid URLs in the batch so a mixed request is rejected in full.
    if (model)
      model->receiveFiles({url});
    return true;
  }
};
