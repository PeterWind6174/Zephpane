#pragma once
#include <QDeadlineTimer>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>
class Viewer;

// The Dock helper is a view of this session's local catalog. It has no
// network endpoint and cannot supply an executable, arguments or a path.
class StartMenuBridge final : public QObject {
  Q_OBJECT
  friend class ViewerTests;
  Viewer &viewer;
  QTimer refresh;
  QPointer<QProcess> process;
  QDeadlineTimer retry;
  quint64 generation{};
  QString language, theme;
  bool preview{}, desktop{}, paused{}, launch{}, allowPin{};
  QHash<QString, QVariantMap> targets;
  QHash<QString, QString> art, targetKeys;
  QSet<QString> pendingArt;
  bool needCatalog{true}, showQueued{};
  QByteArray previous;
  bool eligible() const;
  bool canPin() const;
  void schedule();
  void queueUpdate();
  QJsonObject iconUpdates(const QStringList &priority = {});
  bool sendShow(bool toggle = false);
  void start();
  void sync();
  QJsonObject snapshot();
  QVariantMap currentTarget(const QString &key) const;
  bool accept(const QJsonObject &request);
public:
  explicit StartMenuBridge(Viewer &viewer);
  static QString executable();
  void close();
  quint64 activeSession() const;
  quint64 shortcutSession() const;
  bool showFromMenu();
  bool showByShortcut(quint64 session);
signals:
  void shortcutChanged();
};
