#pragma once
#include "peer.h"
#include "sound.h"
#include <QElapsedTimer>
#include <QJsonObject>
#include <QMap>
#include <QObject>
#include <QTimer>
#include <QVariantList>
#include <functional>
#include <map>

class SoundCenter final : public QObject {
  Q_OBJECT
  Q_PROPERTY(QVariantList channels READ channels NOTIFY changed)
  Q_PROPERTY(bool granted READ granted NOTIFY changed)
  Q_PROPERTY(bool personal READ personal NOTIFY controlsChanged)
  Q_PROPERTY(bool listening READ listening NOTIFY controlsChanged)
  Q_PROPERTY(bool muteWindows READ muteWindows NOTIFY controlsChanged)
  Q_PROPERTY(bool outputMuted READ outputMuted NOTIFY controlsChanged)
  Q_PROPERTY(bool muteError READ muteError NOTIFY controlsChanged)
public:
  SoundCenter();
  ~SoundCenter();
  std::function<quint64(QJsonObject)> command;
  void bind(zeph::Peer *, uint32_t rights, quint64 epoch, bool fusion,
            bool suspended, bool owner = false, const QJsonObject &status = {},
            bool playOnConnect = true);
  void catalog(const QMap<int, QJsonObject> &sources,
               const QMap<QString, QJsonObject> &apps);
  void close();
  void event(QJsonObject message);
  QVariantList channels() const { return rows; }
  bool granted() const { return enabled; }
  bool personal() const { return systemOwner && enabled; }
  bool listening() const;
  bool muteWindows() const { return mute; }
  bool outputMuted() const { return muted; }
  bool muteError() const { return failedMute; }
  Q_INVOKABLE bool setListening(bool on);
  Q_INVOKABLE bool setWindowsMute(bool on);
  Q_INVOKABLE bool listen(int id, bool low);
  Q_INVOKABLE void stop(int id);
  Q_INVOKABLE void volume(int id, int level);
  Q_INVOKABLE void stopAll();
signals:
  void changed();
  void controlsChanged();

private:
  struct Channel;
  std::map<int, std::unique_ptr<Channel>> channelsById;
  zeph::Peer *connection{};
  uint32_t scope{};
  quint64 epoch{};
  bool fusion{}, enabled{}, systemOwner{}, systemWanted{true}, appliedDefault{};
  bool mute{true}, muted{}, failedMute{};
  unsigned lastControls{};
  void outputState(const QJsonObject &status);
  void clearStreams();
  QTimer timer;
  QElapsedTimer last;
  QVariantList rows;
  std::unique_ptr<zeph::SoundBus> audio;
  void end(Channel &ch, QString state, bool request);
  void refresh();
  void poll();
};
#ifdef ZP_FIXTURE_BINARY
bool silentQueueCheck();
#endif
