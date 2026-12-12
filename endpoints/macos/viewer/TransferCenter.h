#pragma once
#include "exchange.h"
#include "peer.h"
#include <QHash>
#include <QObject>
#include <QTimer>
#include <QVariantMap>

class TransferCenter final : public QObject {
  Q_OBJECT
  Q_PROPERTY(QVariantMap state READ state NOTIFY changed)
  Q_PROPERTY(QVariantList local READ local NOTIFY listsChanged)
  Q_PROPERTY(QVariantList remote READ remote NOTIFY listsChanged)
  Q_PROPERTY(QVariantList history READ history NOTIFY listsChanged)
public:
  TransferCenter();
  void bind(zeph::Peer *peer, uint32_t rights, bool writeback, QString root);
  void close();
  QVariantMap state() const { return info; }
  QVariantList local() const { return panes[0].entries; }
  QVariantList remote() const { return panes[1].entries; }
  QVariantList history() const { return recent; }
  Q_INVOKABLE bool start();
  Q_INVOKABLE bool reveal();
  Q_INVOKABLE bool browse(bool remote, QString target);
  Q_INVOKABLE int copyItems(bool fromHost, QStringList paths);
  bool paste(bool fromHost, const QStringList &paths);
  Q_INVOKABLE bool writeBack(QString path);
  Q_INVOKABLE void pause(bool value);
  Q_INVOKABLE void cancel();
  Q_INVOKABLE void limit(int kib);
  Q_INVOKABLE void clearHistory();
signals:
  void changed();
  void listsChanged();

private:
  struct Pane {
    uint64_t request{};
    QString directory;
    QVariantList entries;
  } panes[2];
  struct Original {
    std::string remote, hash;
  };
  QHash<QString, Original> originals;
  zeph::Peer *connection = nullptr;
  uint32_t allowed{};
  bool canEdit{};
  int cap = 0, lastError = 0;
  QTimer tick;
  std::unique_ptr<zeph::Exchange> exchange;
  QString folder;
  QVariantMap info;
  QVariantList recent;
  QStringList pastePending;
  bool pasteFromHost = false;
  void update();
  void process();
  void collect(int side, zeph::FileResult &r);
};
