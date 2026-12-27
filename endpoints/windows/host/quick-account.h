#pragma once

#include "workspace.h"
#include "../../ui/ServiceProfile.h"
#include <QJsonObject>
#include <QObject>
#include <QTimer>
#include <QVariantMap>
#include <set>

// The workspace owns one login attempt. Only a verified service ticket can
// pass its client to the host worker. Local approval remains independent.
class QuickAccount final : public QObject {
  Q_OBJECT
  Q_PROPERTY(QVariantMap serviceProfile READ serviceProfile NOTIFY changed)
  Q_PROPERTY(bool hasLogin READ hasLogin NOTIFY changed)
  Q_PROPERTY(bool automatic READ automatic NOTIFY changed)
  Q_PROPERTY(bool reconnect READ reconnect NOTIFY changed)
  Q_PROPERTY(bool active READ active NOTIFY changed)
  Q_PROPERTY(QVariantMap status READ status NOTIFY changed)
  Q_PROPERTY(QString issue READ issue NOTIFY changed)
  Q_PROPERTY(QString ticket READ ticket NOTIFY changed)
  Q_PROPERTY(bool reviewing READ reviewing NOTIFY changed)
  Q_PROPERTY(bool waiting READ waiting NOTIFY changed)

public:
  explicit QuickAccount(Workspace &home);
  // Login and roster changes do not own the single media worker.
  std::function<bool()> canAccept;
  std::shared_ptr<zeph::ServiceClient> takeVerified() {
    return std::move(verifiedClient);
  }
  bool begin();
  bool startSaved(bool startup);
  bool recover();
  void suspend();
  bool hasLogin() const { return loginUntil > 0; }
  bool automatic() const { return hasLogin() && saved.automatic; }
  bool reconnect() const { return hasLogin() && saved.retry; }
  QVariantMap serviceProfile() const {
    const auto &p = saved;
    auto form = p.form();
    if (!form.isEmpty())
      form.insert("link", zeph::fields::share(p.origin, p.pin, p.mode, p.node));
    return form;
  }
  Q_INVOKABLE QVariantMap importServer(QString text) const {
    return zeph::fields::serverLink(text);
  }
  // Display only. A grant still requires the live, signed request and the
  // independent local permission check in trustedLimit() and the media host.
  bool listedForDisplay(const std::string &binding) const {
    return editing && shown.value("state") == "online" && roster.contains(binding);
  }
  Q_INVOKABLE void signOut();
  Q_INVOKABLE void forgetServer();
  Q_INVOKABLE bool resumeLogin();
  Q_INVOKABLE bool loginOption(QString key, bool enabled);
  bool resume(std::shared_ptr<zeph::ServiceClient> login);
  bool active() const { return editing; }
  const zeph::ServiceClient *activeSession() const { return client.get(); }
  QVariantMap status() const { return shown; }
  QString issue() const { return error; }
  QString ticket() const { return revision; }
  bool reviewing() const { return checking; }
  bool waiting() const { return !submitted.isEmpty(); }
  Q_INVOKABLE void signIn(QString origin, QString pin, QString login,
                          QString password, QString mode, QString node,
                          QVariantMap options = {});
  Q_INVOKABLE bool decide(const QString &action, const QString &ticket);
  Q_INVOKABLE bool reviewDevice(const QString &action, const QString &device,
                                const QString &publicKey, const QString &ticket);
  Q_INVOKABLE void cancel();

Q_SIGNALS:
  void changed();
  void rosterChanged();
  void verified();

private:
  friend class HostWorkspaceTest;
  Workspace &home;
  std::shared_ptr<zeph::ServiceClient> client, verifiedClient;
  QTimer poll, reconnectTimer;
  zeph::ServiceProfile saved;
  qint64 loginUntil{};
  int failures{};
  bool liveSaved{}, restoring{};
  std::unique_ptr<zeph::ServiceLogin> attempt;
  bool load(zeph::ServiceLogin &login) const;
  bool store(const zeph::ServiceLogin &login);
  bool removeLogin(bool eraseProfile);
  bool authenticate(QString &password);
  bool confirmed(const QJsonObject &status);
  std::set<std::string> roster;
  QVariantMap shown;
  QString error, revision, submitted, pendingDevice, request;
  std::optional<Workspace::HdUpgrade> offeredHd, approvedHd;
  std::optional<Workspace::HdUpgrade> hdOffer(const QJsonObject &incoming) const;
  bool editing{}, checking{};
  void renew();
  void clear(const QString &problem);
  void tick();
  uint32_t trustedLimit(const QJsonObject &incoming) const;
  void update(const QJsonObject &event);
  QJsonObject deviceCommand(const QString &action, const QString &device,
                            const QString &publicKey, const QString &ticket) const;
  bool submit(const QString &action, const QJsonObject &next);
  QJsonObject command(const QString &action, const QString &ticket) const;
};
