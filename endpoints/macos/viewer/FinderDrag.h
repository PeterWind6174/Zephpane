#pragma once
#include <QList>
#include <QString>
#include <QTemporaryDir>
#include <QUrl>
#include <atomic>
#include <functional>
#include <memory>

class QWindow;
namespace zeph::finder {
// Only the bridge ever sees the destination supplied by the receiver.
// Downloads use disposable, per-item roots and are requested after drop.
using Session = std::shared_ptr<std::atomic_bool>;
using Staging = std::shared_ptr<QTemporaryDir>;
using Ready = std::function<void(Staging)>;
struct Promise {
  QString name;
  bool folder{};
  Session session;
  std::function<void(Ready)> request;
  std::function<void(bool saved, bool copy)> published{};
};
bool begin(QWindow *window, QList<Promise> items);
void reveal(const QString &path);
bool choose(QWindow *window, std::function<void(QList<QUrl>)> picked);

#ifdef ZP_VIEWER_BINARY
// Exercise the real NSFilePromiseProvider delegate with an isolated receiver.
void fulfill(Promise item, QString target, std::function<void(bool)> done,
             bool cancelled = false);
bool readable(Promise item);
#endif
} // namespace zeph::finder
