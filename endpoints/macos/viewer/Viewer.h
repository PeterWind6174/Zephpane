#pragma once
#include "peer.h"
#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QSet>
#include <QTemporaryDir>
#include <QTimer>
#include <QVariantList>
#include <map>
class Viewer : public QObject {
  friend class ViewerTests;
  Q_OBJECT
  Q_PROPERTY(QString localAddress READ localAddress CONSTANT)
  Q_PROPERTY(QString status READ status NOTIFY changed)
  Q_PROPERTY(QString route READ route NOTIFY changed)
  Q_PROPERTY(bool connected READ connected NOTIFY changed)
  Q_PROPERTY(bool fusion READ fusion NOTIFY changed)
  Q_PROPERTY(QVariantList screens READ screens NOTIFY changed)
  Q_PROPERTY(QVariantList entries READ entries NOTIFY changed)
public:
  Viewer();
  ~Viewer();
  QString localAddress() const;
  QString status() const { return note; }
  QString route() const { return path; }
  bool connected() const { return epoch != 0; }
  bool fusion() const { return isFusion; }
  QVariantList screens() const;
  QVariantList entries() const;
  Q_INVOKABLE void connectHost(QString address);
  Q_INVOKABLE void disconnectHost();
  Q_INVOKABLE void switchMode();
  Q_INVOKABLE void selectDisplay(QString display);
  Q_INVOKABLE void selectEntry(QVariantMap entry);
signals:
  void changed();
  void operationFinished(const QJsonObject &ack);

private:
  struct Agent {
    QProcess process;
    QString app;
    QMap<int, QByteArray> frames;
    QSet<qint64> displayed;
    int previous = 0, shownTrack = 0, windowCount = 0;
    bool busy = false;
  };
  QTimer timer;
  QTemporaryDir bundles;
  std::unique_ptr<zeph::Peer> peer;
  QString note = QStringLiteral("等待连接"), path, device, endpoint;
  bool isFusion = false;
  unsigned long long epoch = 0, sequence = 0, revision = 0;
  QMap<int, QJsonObject> sources;
  QMap<QString, QJsonObject> apps;
  QStringList displays;
  std::map<QString, std::unique_ptr<Agent>> agents;
  QJsonObject pendingActivation;
  quint64 activationOp = 0;
  void requestActivation();
  void confirmActivation(const QJsonObject &ack);
  void tick();
  void receive(QJsonObject j);
  quint64 send(QJsonObject j);
  void clear();
  void stopAgent(const QString &key);
  Agent *ensureAgent(const QString &key);
  void source(const QJsonObject &j);
  void frame(zeph::Frame f);
  void pump(Agent &);
  void readAgent(Agent &);
  static void write(Agent &, QByteArray data);
};
