#pragma once
#include <QJsonObject>
#include <QLocalServer>
#include <QPointer>
#include <QSet>
#include <QTemporaryDir>
#include <QVariantList>
#include <functional>

class AgentBridge final : public QObject {
public:
  using Done = std::function<void(QJsonObject)>;
  using Call = std::function<void(QString, QJsonObject, Done)>;
  Call request;
  std::function<void(QString)> cancel;
  std::function<void()> changed;
  explicit AgentBridge(QObject *parent = nullptr);
  ~AgentBridge() override;
  QString issue(QString name, bool input, bool capture, QSet<int> windows = {},
                bool oneShot = false);
  void revoke(QString id = {});
  bool retireWindow(int window);
  QVariantList clients() const;
  static int stdio(const QString &ticket);

private:
  struct Ticket {
    QString id, label, path, token;
    bool input{}, capture{}, oneShot{};
    QSet<int> windows;
  };
  QTemporaryDir root{"/tmp/zephpane-mcp-XXXXXX"};
  QLocalServer server;
  QMap<QString, Ticket> tickets;
  void accept();
  void handle(QLocalSocket *s, QJsonObject envelope);
  void dispatch(const Ticket &ticket, QString name, QJsonObject args,
                Done done);
};
