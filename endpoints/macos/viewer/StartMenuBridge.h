#pragma once
#include <QDeadlineTimer>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QProcess>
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
  bool preview{}, desktop{}, paused{}, launch{};
  QHash<QString, QVariantMap> targets;
  QHash<QString, QString> art;
  QByteArray previous;
  bool eligible() const;
  void schedule();
  void start();
  void sync();
  QJsonObject snapshot();
  QVariantMap currentTarget(const QString &key) const;
  bool accept(const QJsonObject &request);
public:
  explicit StartMenuBridge(Viewer &viewer);
  void close();
  quint64 shortcutSession() const;
  bool showByShortcut(quint64 session);
signals:
  void shortcutChanged();
};
