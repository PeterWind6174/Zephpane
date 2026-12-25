#pragma once
#include "exchange.h"
#include <QDeadlineTimer>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QTimer>
#include <QSet>
#include <QUrl>
#include <QVariantMap>
class Viewer;
class DocumentCenter final : public QObject {
  Q_OBJECT
  friend class ViewerTests;
  Q_PROPERTY(QVariantMap offer READ offer NOTIFY offerChanged)
  Q_PROPERTY(QVariantList items READ items NOTIFY changed)
public:
  explicit DocumentCenter(Viewer &owner);
  QVariantMap offer() const { return review; }
  QVariantList items() const;
  Q_INVOKABLE bool preview(QList<QUrl> urls);
  bool inspect(QList<QUrl> urls, QString app = {}, QString pinnedDevice = {},
               bool explicitDrop = false);
  void receiveFiles(QList<QUrl> urls);
  bool offerShortcut(QVariantMap shortcut, QList<QUrl> urls);
  Q_INVOKABLE bool connectForReview(QString ticket);
  void cancelOpening();
  bool requestingFiles() const { return readiness.isActive(); }
  Q_INVOKABLE bool accept(QString token, QString mode, QString app,
                          bool remember, bool recursive);
  Q_INVOKABLE void dismiss();
  Q_INVOKABLE bool saveToWindows(QString path, QString remote);
  Q_INVOKABLE bool retrieve(QString key);
  Q_INVOKABLE bool publish(QString key, QString digest);
  Q_INVOKABLE bool remove(QString key);
  Q_INVOKABLE bool reveal(QString key);
  void reset();
  void finish(const zeph::FileResult &result);
  void reply(const QJsonObject &ack);
  bool supportsOpen{}, supportsPaste{}, supportsDrop{}, supportsSendHere{};
  bool acceptsWindowDrop() const;
  void previewDrop(const QJsonObject &source, const QJsonObject &location, qint64 serial);
  QJsonObject dropHint(const QJsonObject &source, const QJsonObject &reply);
  bool dropOnWindow(const QList<QUrl> &urls, const QJsonObject &source, const QJsonObject &location);
  bool droppingFiles() const { return !windowDrop.ticket.isEmpty(); }
  bool acceptsPaste() const;
  bool pastingFiles() const { return paste.board != 0; }
  bool pasteFromFinder(const QJsonObject &source, uint64_t sequence);
  void cancelPaste();
signals:
  void offerChanged();
  void presented();
  void changed();
  void showDocuments();
  void directResult(QString phase);

private:
  Viewer &v;
  uint64_t directWrite{};
  bool personalEdit() const;
  struct Preview {
    quint64 op{}, epoch{};
    qint64 generation{}, serial{};
    quint32 input{};
    int id{};
  } pendingDropHint;
  struct WindowDrop {
    QString ticket;
    int source{};
    uint64_t epoch{}, op{};
    QList<zeph::FileJob> uploads;
    QSet<uint64_t> jobs;
    quint64 bytes{};
    int count{};
    bool committing{}, conflict{};
  } windowDrop;
  void abortDrop(const QString &reason = {});
  void dropReply(const QJsonObject &ack);
  void waitForDrop();
  struct Paste {
    uint64_t board{}, epoch{}, op{};
    uint32_t input{}, clip{};
    qint64 generation{};
    QJsonObject request;
    QList<zeph::FileJob> uploads;
    QSet<uint64_t> jobs;
    bool committing{};
  } paste;
  bool currentPaste() const;
  void pasteReply(const QJsonObject &ack);
  struct Document {
    QString id, local, remote, mode, original, state, app, opening, incoming,
        proposed, result;
    std::shared_ptr<ZpFiles> grant;
    uint64_t job{}, op{}, epoch{};
    uint32_t inputVersion{};
    qint64 viewerGeneration{};
    int error{};
    bool folder{}, direct{}, transferView{};
  };
  bool canReturn(const Document &doc) const;
  bool sameView(const Document &doc) const;
  struct Pick {
    QString path, name, parent;
    bool folder{};
  };
  QList<Document> docs;
  QList<Pick> choices;
  QList<QUrl> opening;
  // Finder launch requests never authorize data access. This short-lived
  // batch holds only URLs until both a connection and a review are requested.
  struct FinderRequest {
    QString key, device, handler;
    QList<QUrl> urls;
    QDeadlineTimer expiry;
    bool connected{};
  };
  FinderRequest proposedLaunch, pendingLaunch;
  QTimer readiness;
  void matchLaunch();
  QVariantMap review;
  QString setting;
  bool canOpen(QString app) const;
  Document *find(QString key);
  void open(Document &item);
  void report(QString code);
};
