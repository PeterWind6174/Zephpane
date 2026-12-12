#pragma once
#include "AgentBridge.h"
#include "FrameMemory.h"
#include "peer.h"
#include <QDeadlineTimer>
#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QSet>
#include <QSettings>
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
  Q_PROPERTY(bool preview READ preview NOTIFY changed)
  Q_PROPERTY(bool paused READ paused NOTIFY changed)
  Q_PROPERTY(int grants READ grants NOTIFY changed)
  Q_PROPERTY(bool allScreens READ allScreens NOTIFY changed)
  Q_PROPERTY(QString selectedScreen READ selectedScreen NOTIFY changed)
  Q_PROPERTY(QVariantMap preferences READ preferences NOTIFY changed)
  Q_PROPERTY(QVariantList monitors READ monitors NOTIFY changed)
  Q_PROPERTY(QVariantList screens READ screens NOTIFY changed)
  Q_PROPERTY(QVariantList entries READ entries NOTIFY changed)
  Q_PROPERTY(QVariantList clients READ clients NOTIFY changed)
  Q_PROPERTY(bool agentsPaused READ agentsPaused NOTIFY changed)
  Q_PROPERTY(QString layoutDisplay READ layoutDisplay NOTIFY changed)
  Q_PROPERTY(bool panelExcluded READ panelExcluded NOTIFY changed)
  Q_PROPERTY(QStringList activity READ activity NOTIFY changed)
public:
  Viewer();
  ~Viewer();
  QString localAddress() const;
  QString status() const { return note; }
  QString route() const { return path; }
  bool connected() const { return epoch != 0; }
  bool fusion() const { return isFusion; }
  bool preview() const { return isPreview; }
  bool paused() const { return suspended; }
  int grants() const { return int(rights); }
  bool allScreens() const { return multi; }
  QString selectedScreen() const { return displayedScreen; }
  QVariantMap preferences() const { return prefs; }
  QVariantList monitors() const;
  QVariantList screens() const;
  QVariantList entries() const;
  QVariantList clients() const { return broker.clients(); }
  QStringList activity() const { return audit; }
  bool agentsPaused() const { return automationPaused; }
  QString layoutDisplay() const { return movedDisplay; }
  bool panelExcluded() const { return privateOverlay; }
  Q_INVOKABLE quint64 moveToDisplay(int id, QString screen);
  Q_INVOKABLE quint64 restoreLayout();
  Q_INVOKABLE QString enableAgent(QString name, bool input, bool capture,
                                  QVariantList ids);
  Q_INVOKABLE void disableAgent(QString key);
  Q_INVOKABLE void pauseAgents(bool value);
  Q_INVOKABLE void connectHost(QString address);
  Q_INVOKABLE void disconnectHost();
  Q_INVOKABLE void switchMode();
  Q_INVOKABLE void selectDisplay(QString display);
  Q_INVOKABLE void showDesktop(QString display, bool temporary, bool all);
  Q_INVOKABLE void hidePreview();
  Q_INVOKABLE void setPreference(QString key, QVariant value);
  Q_INVOKABLE void localAction(QString kind, int id);
  Q_INVOKABLE void selectEntry(QVariantMap entry);
signals:
  void changed();
  void operationFinished(const QJsonObject &ack);

private:
  struct Agent {
    QProcess process;
    QString app;
    zeph::FrameMemory shared;
    QMap<int, zeph::Frame> frames;
    QSet<qint64> displayed;
    int previous = 0, shownTrack = 0, windowCount = 0;
    qint64 outstanding = 0;
    QSet<qint64> decoded;
    bool busy = false;
  };
  QTimer timer;
  AgentBridge broker;
  QStringList audit;
  bool automationPaused{};
  struct Pending {
    QString key, action;
    quint64 op{};
    AgentBridge::Done done;
    QByteArray image;
    QDeadlineTimer expiry;
    bool writing{};
  } pending;
  void setupAutomation();
  void automationCall(QString client, QJsonObject args, AgentBridge::Done done);
  void automationReply(const QJsonObject &j);
  void cancelAutomation(QString why, bool notify = true);
  void finishAutomation(QJsonObject value);
  void automationTick();
  void readAX(Agent &a, QJsonObject request);
  QTemporaryDir bundles;
  std::unique_ptr<zeph::Peer> peer;
  QString note = QStringLiteral("等待连接"), path, device, endpoint;
  bool isFusion = false;
  bool isPreview = false, suspended = false, multi = false;
  uint32_t rights{}, inputVersion{};
  QString displayedScreen;
  QString movedDisplay;
  bool privateOverlay{};
  QMap<QString, QJsonObject> displayInfo;
  QSet<QString> parked;
  QVariantMap prefs;
  QSettings settings{QStringLiteral("org.zephpane"), QStringLiteral("viewer")};
  void applyAccess(const QJsonObject &j);
  void configure(Agent &a);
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
