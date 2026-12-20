#pragma once
#include "FolderDiff.h"
#include "peer.h"
#include <QHash>
#include <QObject>
#include <QTimer>
#include <QVariantMap>

class TransferCenter final : public QObject {
  Q_OBJECT
  friend class DocumentCenter;
  friend class DataControls;
  friend class DropCenter;
  Q_PROPERTY(QVariantMap state READ state NOTIFY changed)
  Q_PROPERTY(QVariantList local READ local NOTIFY listsChanged)
  Q_PROPERTY(QVariantList remote READ remote NOTIFY listsChanged)
  Q_PROPERTY(QVariantList history READ history NOTIFY listsChanged)
  Q_PROPERTY(QVariantMap syncState READ syncState NOTIFY syncChanged)
public:
  TransferCenter();
  void bind(zeph::Peer *peer, uint32_t rights, bool writeback, QString root,
            int version = 0, bool selected = false, bool recycle = false,
            QStringList locations = {});
  void close();
  bool hasWork() const;
  Q_INVOKABLE bool validFolderName(bool remote, QString parent,
                                   QString name) const;
  QVariantMap state() const { return info; }
  QVariantList local() const { return panes[0].entries; }
  QVariantList remote() const { return panes[1].entries; }
  QVariantList history() const { return recent; }
  QVariantMap syncState() const { return review; }
  Q_INVOKABLE bool compareFolders();
  Q_INVOKABLE bool selectAdditions(QString token, int direction);
  Q_INVOKABLE bool chooseSync(QString token, int index, int direction);
  Q_INVOKABLE bool applySync(QString token, bool confirmReplacements);
  Q_INVOKABLE void dismissSync();
  Q_INVOKABLE bool start();
  Q_INVOKABLE bool reveal();
  Q_INVOKABLE bool browse(bool remote, QString target);
  Q_INVOKABLE int copyItems(bool fromHost, QStringList paths);
  bool paste(bool fromHost, const QStringList &paths);
  Q_INVOKABLE bool createFolder(bool remote, QString parent, QString name);
  Q_INVOKABLE bool previewRecycle(QString path);
  Q_INVOKABLE bool confirmRecycle(QString token);
  Q_INVOKABLE void dismissRecycle();
  Q_INVOKABLE bool writeBack(QString path);
  Q_INVOKABLE bool restore(QString ticket);
  Q_INVOKABLE void pause(bool value);
  Q_INVOKABLE void cancel();
  Q_INVOKABLE void limit(int kib);
  Q_INVOKABLE void clearHistory();
signals:
  void changed();
  void listsChanged();
  void syncChanged();
  void closed();
  void completed(const zeph::FileResult &result);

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
  uint64_t submitWriteBack(const QString &path);
  zeph::Peer *connection = nullptr;
  uint32_t allowed{};
  bool supportsNewFolder{};
  bool canEdit{}, canCompare{}, canRestore{}, selectedFolder{}, canRecycle{};
  uint64_t previewId{}, mutationId{};
  zeph::FileJob preview;
  QVariantMap removal;
  bool idle() const;
  void forgetTicket(const QString &ticket);
  QHash<QString, zeph::FileJob> backups;
  // Local-only display paths. Never attach them to a wire request.
  QHash<quint64, QString> documentRoots;
  FolderDiff diff;
  QVariantMap review;
  uint64_t syncId{};
  bool cancelling{};
  std::deque<zeph::FileJob> tasks;
  void clearReview();
  void publishDiff();
  void syncResult(const zeph::FileResult &result);
  void nextSync();
  int cap = 0, lastError = 0;
  QTimer tick;
  std::unique_ptr<zeph::Exchange> exchange;
  QString folder;
  QStringList places;
  QVariantMap info;
  QVariantList recent;
  QStringList pastePending;
  bool pasteFromHost = false;
  void update();
  void process();
  void collect(int side, zeph::FileResult &r);
};
