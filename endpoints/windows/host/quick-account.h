#pragma once

#include "workspace.h"
#include <QJsonObject>
#include <QObject>
#include <QTimer>
#include <QVariantMap>

// The workspace owns one login attempt. Only a verified service ticket can
// pass its client to the host worker. Local approval remains independent.
class QuickAccount final : public QObject {
  Q_OBJECT
  Q_PROPERTY(bool active READ active NOTIFY changed)
  Q_PROPERTY(QVariantMap status READ status NOTIFY changed)
  Q_PROPERTY(QString issue READ issue NOTIFY changed)
  Q_PROPERTY(QString ticket READ ticket NOTIFY changed)
  Q_PROPERTY(bool reviewing READ reviewing NOTIFY changed)
  Q_PROPERTY(bool waiting READ waiting NOTIFY changed)

public:
  explicit QuickAccount(Workspace &home);
  bool begin();
  bool resume(std::shared_ptr<zeph::ServiceClient> login);
  bool active() const { return editing; }
  QVariantMap status() const { return shown; }
  QString issue() const { return error; }
  QString ticket() const { return revision; }
  bool reviewing() const { return checking; }
  bool waiting() const { return !submitted.isEmpty(); }
  Q_INVOKABLE void signIn(QString origin, QString pin, QString login,
                          QString password, QString mode, QString node);
  Q_INVOKABLE bool decide(const QString &action, const QString &ticket);
  Q_INVOKABLE void cancel();

Q_SIGNALS:
  void changed();
  void verified();
  void returned();

private:
  friend class HostWorkspaceTest;
  Workspace &home;
  std::shared_ptr<zeph::ServiceClient> client;
  QTimer poll;
  QVariantMap shown;
  QString error, revision, submitted, pendingDevice, request;
  bool editing{}, checking{};
  void renew();
  void clear(const QString &problem);
  void tick();
  uint32_t trustedLimit(const QJsonObject &incoming) const;
  void update(const QJsonObject &event);
  QJsonObject command(const QString &action, const QString &ticket) const;
};
