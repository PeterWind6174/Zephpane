#pragma once
#include "FolderDiff.h"
#include "peer.h"
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include <QVariantMap>

class DocumentCenter;
class TransferCenter final : public QObject {
  Q_OBJECT
  friend class DocumentCenter;
  friend class DataControls;
  friend class DropCenter;
  friend class Viewer;
  friend class ViewerTests;
  Q_PROPERTY(QVariantMap state READ state NOTIFY changed)
  Q_PROPERTY(QVariantList local READ local NOTIFY listsChanged)
  Q_PROPERTY(QVariantList remote READ remote NOTIFY listsChanged)
  Q_PROPERTY(QVariantList history READ history NOTIFY listsChanged)
  Q_PROPERTY(int waitingCopies READ waitingCopies NOTIFY listsChanged)
  Q_PROPERTY(int reviewCount READ reviewCount NOTIFY listsChanged)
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
  QString menuProgress(const QString &language, bool compact) const;
  QVariantList local() const { return panes[0].entries; }
  QVariantList remote() const { return panes[1].entries; }
  QVariantList history() const { return waiting.isEmpty() ? recent : waiting + recent; }
  int waitingCopies() const { return static_cast<int>(waiting.size()); }
  int reviewCount() const { return unconfirmedFiles; }
  Q_INVOKABLE void dismissFileNotice();
  QVariantMap syncState() const { return review; }
  Q_INVOKABLE bool compareFolders();
  Q_INVOKABLE bool selectAdditions(QString token, int direction);
  Q_INVOKABLE bool chooseSync(QString token, int index, int direction);
  Q_INVOKABLE bool applySync(QString token, bool confirmReplacements);
  Q_INVOKABLE void dismissSync();
  Q_INVOKABLE bool start();
  Q_INVOKABLE bool reveal();
  Q_INVOKABLE bool browse(bool remote, QString target);
  Q_INVOKABLE bool locate(QVariantMap record);
  Q_INVOKABLE bool locateReceipt(qint64 seq);
  Q_INVOKABLE int copyItems(bool fromHost, QStringList paths);
  bool paste(bool fromHost, const QStringList &paths);
  Q_INVOKABLE bool createFolder(bool remote, QString parent, QString name);
  Q_INVOKABLE bool previewRecycle(QString path);
  Q_INVOKABLE bool confirmRecycle(QString token);
  Q_INVOKABLE void dismissRecycle();
  Q_INVOKABLE bool writeBack(QString path);
  Q_INVOKABLE bool restore(QString ticket, bool asCopy = false);
  Q_INVOKABLE bool retry(QString ticket);
  Q_INVOKABLE bool dismissInterrupted(QString ticket);
  Q_INVOKABLE void pause(bool value);
  Q_INVOKABLE void cancel();
  Q_INVOKABLE void limit(int kib);
  Q_INVOKABLE void clearHistory();
signals:
  void changed();
  void listsChanged();
  void reviewNeeded();
  void located(bool remote, QString path);
  void syncChanged();
  void closed();
  void completed(const zeph::FileResult &result);

private:
  struct Rate {
    uint64_t id{}, bytes{}, lastBytes{};
    qint64 sampled{}, advanced{};
    double perSecond{};
    bool waiting{};
    void observe(const zeph::FileProgress &progress, qint64 nowMs);
  } rate;
  struct Pane {
    uint64_t request{};
    QString directory;
    QVariantList entries;
    QString locateTarget;
  } panes[2];
  struct Original {
    std::string remote, hash;
  };
  QHash<QString, Original> originals;
  uint64_t submitWriteBack(const QString &path);
  zeph::Peer *connection = nullptr;
  uint32_t allowed{};
  bool supportsNewFolder{}, supportsCopyRestore{};
  bool canEdit{}, canCompare{}, canRestore{}, selectedFolder{}, canRecycle{};
  uint64_t previewId{}, mutationId{};
  zeph::FileJob preview;
  QVariantMap removal;
  bool idle() const;
  void forgetTicket(const QString &ticket);
  QHash<QString, zeph::FileJob> backups, retries;
  QHash<quint64, zeph::FileJob> copies;
  // Includes folders for display only. They are never resumable jobs.
  QSet<quint64> paneCopies;
  int submitCopies(bool fromHost, const QStringList &paths, bool explicitCopy);
  QPointer<DocumentCenter> documents;
  struct Interrupted {
    // Already delivered edits only, in memory. No job, UI ticket, write
    // instruction or pending launch can be replayed when the peer returns.
    struct Edit {
      QString local, remote, original;
      std::shared_ptr<ZpFiles> selection;
    };
    struct Item {
      zeph::FileJob job;
      quint64 bytes{}, total{};
      bool committing{};
    };
    QString root;
    QStringList locations;
    uint32_t grant{};
    int rate{};
    QList<Item> items;
    QString editDevice;
    QList<Edit> edits;
    int unconfirmed{};
    int count() const { return unconfirmed + int(items.size() + edits.size()); }
    bool empty() const { return !count(); }
    // A change of identity/route discards every path, operation and file
    // grant. The only thing the next personal session needs is the count.
    void forgetJobs() {
      const auto outstanding = count();
      *this = {};
      unconfirmed = outstanding;
    }
  };
  Interrupted interrupted() const;
  void offerInterrupted(Interrupted saved);
  Interrupted retired;
  int unconfirmedFiles{};
  QHash<quint64, QString> restoringTickets;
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
  quint64 finishSeq = 0;
  QVariantMap lastFinished;
  // Native recipients can finish after the last byte. Never expose the
  // delivery ticket to QML or let a late reply complete a different item.
  QHash<QString, QVariantMap> confirming;
  // One Finder selection goes to a single Windows destination. The first
  // job identifies the card for the entire gesture, including final delivery.
  QList<quint64> windowBatch;
  void waitForDelivery(quint64 id, const QString &token, int count = 1, quint64 total = 0);
  void finishDelivery(const QString &token, bool saved, bool savedCopy = false,
                      const QString &placed = {});
  QTimer tick;
  std::unique_ptr<zeph::Exchange> exchange;
  QString folder;
  QStringList places;
  QVariantMap info;
  QVariantList recent, waiting;
  QStringList pastePending;
  bool pasteFromHost = false;
  void update();
  void process();
  void collect(int side, zeph::FileResult &r);
};
