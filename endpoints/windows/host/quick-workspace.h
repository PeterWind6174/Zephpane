#pragma once
#include "quick-account.h"
#include "quick-entry.h"
#include "quick-scope.h"
#include "workspace.h"
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QVariantMap>
#include <QWindow>
#include <future>
class QQmlApplicationEngine;

class HostWorkspaceModel final : public QObject {
  Q_OBJECT
  Q_PROPERTY(QVariantMap preferences READ preferences NOTIFY settingsChanged)
  Q_PROPERTY(QVariantMap local READ local NOTIFY settingsChanged)
  Q_PROPERTY(QVariantList devices READ devices NOTIFY settingsChanged)
  Q_PROPERTY(QObject *scope READ scope CONSTANT)
  Q_PROPERTY(QObject *server READ server CONSTANT)
  Q_PROPERTY(QString phase READ phase NOTIFY activityChanged)
  Q_PROPERTY(bool busy READ busy NOTIFY activityChanged)
  Q_PROPERTY(bool announcing READ announcing NOTIFY activityChanged)
  Q_PROPERTY(QString build READ build CONSTANT)
  Q_PROPERTY(bool contrast READ contrast CONSTANT)
  Q_PROPERTY(bool reduceMotion READ reduceMotion CONSTANT)

public:
  HostWorkspaceModel(Workspace &home, std::function<int()> start,
                     QuickScope::Scan provider = {});
  ~HostWorkspaceModel() override;
  bool load(QQmlApplicationEngine &engine);
  QVariantMap preferences() const { return appearance; }
  QVariantMap local() const { return config; }
  QVariantList devices() const { return rows; }
  QuickScope *scope() { return &appScope; }
  QuickAccount *server() { return &account; }
  Q_INVOKABLE bool openServer();
  Q_INVOKABLE bool editApps();
  QString phase() const;
  QString build() const;
  bool contrast() const;
  bool reduceMotion() const;
  bool busy() const { return task.valid(); }
  bool announcing() const { return announceTimer.isActive(); }
  Q_INVOKABLE bool setPreference(const QString &key, const QVariant &value);
  Q_INVOKABLE bool saveMac(const QString &address);
  Q_INVOKABLE bool revokeTrust(const QString &ticket);
  Q_INVOKABLE bool share(bool listen, const QString &address);
  Q_INVOKABLE void openLocal(const QString &which);
  Q_INVOKABLE void discover(bool enabled);
  Q_INVOKABLE void stop();
  Q_INVOKABLE void pause(bool value);
  Q_INVOKABLE void refresh();
  Q_INVOKABLE void copyEndpoint(const QString &address);
Q_SIGNALS:
  void settingsChanged();
  void activityChanged();
  void notice(const QString &code);

private:
  Workspace &home;
  QuickScope appScope;
  QuickAccount account;
  std::function<int()> run;
  std::future<int> task;
  Workspace::Stage stage{Workspace::Stage::Idle};
  QTimer poll, announceTimer;
  QPointer<QWindow> window;
  QVariantMap appearance, config;
  QVariantList rows;
  struct SavedDevice {
    std::string key;
    uint32_t rights;
    int64_t since;
  };
  QHash<QString, SavedDevice> deviceChoices;
  bool dialog{};
  bool editable() const {
    return !busy() && !dialog && !appScope.active() && !account.active();
  }
  bool settingsCurrent();
  bool persist(HostOptions options);
  bool start();
  void tick();
  void broadcast();
  void restore();
};
