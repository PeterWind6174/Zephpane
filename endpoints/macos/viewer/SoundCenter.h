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
public:
  SoundCenter();
  ~SoundCenter();
  std::function<quint64(QJsonObject)> command;
  void bind(zeph::Peer *, uint32_t rights, quint64 epoch, bool fusion,
            bool suspended);
  void catalog(const QMap<int, QJsonObject> &sources,
               const QMap<QString, QJsonObject> &apps);
  void close();
  void event(QJsonObject message);
  QVariantList channels() const { return rows; }
  bool granted() const { return enabled; }
  Q_INVOKABLE bool listen(int id, bool low);
  Q_INVOKABLE void stop(int id);
  Q_INVOKABLE void volume(int id, int level);
  Q_INVOKABLE void stopAll();
signals:
  void changed();

private:
  struct Channel;
  std::map<int, std::unique_ptr<Channel>> channelsById;
  zeph::Peer *connection{};
  uint32_t scope{};
  quint64 epoch{};
  bool fusion{}, enabled{};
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
