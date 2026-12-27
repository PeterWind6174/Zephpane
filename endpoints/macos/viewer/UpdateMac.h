#pragma once
#include <QStringList>
#include <QTemporaryDir>
#include <functional>
#include <memory>
class QQuickWindow;
namespace zeph {
QString previousMacVersion();
struct PreparedMacUpdate {
  QString activePath, next, version;
  std::unique_ptr<QTemporaryDir> stage;
};
// The caller verifies both signed bundles before using these same-volume
// operations. A rollback uses the previous slot as the incoming application.
class MacAppSwap {
  const QString app, candidate, previous;
  const bool prior;
  bool reserved{}, switched{};
public:
  MacAppSwap(const QString &active, const QString &next);
  bool activate();
  bool restore();
  bool hasPrevious() const { return prior; }
  bool candidateInStage() const { return !reserved && !switched && candidate != previous; }
};
int prepareMacUpdate(const QString &archive, const QString &version, PreparedMacUpdate &plan);
int startMacUpdate(PreparedMacUpdate &plan);
int finishMacUpdate(const QStringList &args);
void afterUpdateFrame(QQuickWindow &window, std::function<void()> ready);
void observeMacUpdate(QQuickWindow &window, const QStringList &args);
}
