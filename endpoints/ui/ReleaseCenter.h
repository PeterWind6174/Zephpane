#pragma once
#include <QElapsedTimer>
#include <QObject>
#include <QTimer>
#include <QVariantMap>
#include <atomic>
#include <functional>
#include <memory>
struct ReleasePass;
struct ReleasePace {
  int bytesPerSecond{}, secondsLeft{};
  bool resuming{};
  bool operator==(const ReleasePace &) const = default;
};

class ReleaseCenter final : public QObject {
  Q_OBJECT
  Q_PROPERTY(QVariantMap state READ state NOTIFY changed)
  Q_PROPERTY(bool automatic READ automatic WRITE setAutomatic NOTIFY changed)
public:
  ReleaseCenter();
  ~ReleaseCenter() override;
  using Source = std::function<QVariantMap()>;
  void configure(Source, bool background);
  std::function<bool()> mayInstall;
  std::function<const ReleasePass *()> access;
  std::function<quint64(QString, QString)> offer;
  std::function<QPair<QString, bool>()> peer;
  // Only the viewer knows which already trusted device a build belongs to.
  std::function<QString()> peerIdentity;
  std::function<QVariantMap(QString)> previousOffer;
  std::function<void(QString, QVariantMap)> saveOffer;
  using ProtocolRange = QPair<int, int>;
  std::function<ProtocolRange()> peerRange;
  std::function<bool()> canStagePeer, allowRequestedDownload;
  void receipt(quint64 id, bool ok);
  bool requested(const QString &build, QString downloadTicket = {});
  void endPeerRequest();
  QPair<QString, int> outgoingStatus() const;
  ReleasePace downloadPace() const;
  void peerStatus(quint64 id, const QString &step, int percent, ReleasePace pace = {});
  void refreshPeer();
  void profileChanged();
  QVariantMap state() const;
  bool automatic() const { return autoCheck; }
  void setAutomatic(bool enabled);
  Q_INVOKABLE void show();
  Q_INVOKABLE void check();
  Q_INVOKABLE void download();
  Q_INVOKABLE void cancel();
  Q_INVOKABLE void dismiss();
  Q_INVOKABLE void install();
  Q_INVOKABLE void requestPeer();
  Q_INVOKABLE void downloadOnPeer(QString confirmation);
  Q_INVOKABLE void dismissOfferResult();
  Q_INVOKABLE void rollback();
  Q_SIGNALS:
  void changed();
  void present();
  void restart();
private:
  friend class ViewerTests;
  friend class HostWorkspaceTest;
  static bool removeSetup(const QString &root, const QString &relative, const QByteArray &digest);
  static bool matchesPackage(const QString &path, const QByteArray &digest, const std::atomic_bool &cancel);
  struct Task;
  std::shared_ptr<Task> task;
  QTimer poll, schedule, reply, progressTimeout;
  Source source;
  QVariantMap manifest;
  QVariantMap published;
  void recordPublication(QVariantMap dates, const QString &build, qint64 issued);
  int publicationOrder(const QString &installed) const;
  QByteArray binding, selected;
  ProtocolRange companionRange{};
  ProtocolRange previousRange{};
  QString previousCompanion;
  quint64 revision{1};
  int targetProtocol(ProtocolRange other) const;
  QString phase{"idle"}, remote, wanted, companion;
  QString companionId;
  QVariantMap lastOffer;
  QString staged, rollbackBuild;
  bool canOffer{}, autoCheck{true}, backgroundChecks{};
  int error{};
  quint64 request{}, accepted{};
  QString peerStep, requestedTicket;
  int peerPercent{};
  ReleasePace peerPace;
  bool waitingForProgress{};
  qint64 done{}, rate{}, sampleBytes{}, lastSample{};
  bool resuming{};
  QElapsedTimer downloadTime;
  void sendRequest(bool download, const QString &confirmation);
  void applyRequestedDownload();
  void updateProgress(qint64 bytes, qint64 elapsed);
  void launch(bool package);
  void prepare(bool restore);
  void finishInstall(Task &job, int rc);
#ifdef Q_OS_WIN
  void setupClosed(const QString &prior);
#endif
  void finish();
  void discard();
  void fail(int code);
  QByteArray channel() const;
  bool current() const;
  bool peerBusy() const;
  bool refreshOnOpen() const;
};
