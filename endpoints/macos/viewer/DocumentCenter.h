#pragma once
#include "TransferCenter.h"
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
  friend class TransferCenter;
  Q_PROPERTY(QVariantMap offer READ offer NOTIFY offerChanged)
  Q_PROPERTY(QVariantList items READ items NOTIFY changed)
  Q_PROPERTY(bool managed READ managed NOTIFY changed)
public:
  explicit DocumentCenter(Viewer &owner);
  QVariantMap offer() const { return review; }
  QVariantList items() const;
  bool managed() const { return policyAvailable; }
  Q_INVOKABLE QVariantList associations() const;
  Q_INVOKABLE QVariantList associationOptions() const;
  Q_INVOKABLE QVariantMap associationChoice(QString ext) const;
  Q_INVOKABLE QStringList suggestedTypes() const;
  Q_INVOKABLE bool saveRule(QVariantMap choice, QString handler, QString mode, QVariantMap previous);
  void configurePolicy(bool supported);
  void retentionChanged();
  Q_INVOKABLE bool setAssociation(QVariantMap choice, QString handler, QString mode);
  Q_INVOKABLE QString associationShortcut(QString device, QString ext, QString handler);
  Q_INVOKABLE bool forgetAssociation(QString device, QString ext);
  Q_INVOKABLE bool preview(QList<QUrl> urls);
  Q_INVOKABLE QString folderTicket() const;
  Q_INVOKABLE bool copyHere(QList<QUrl> urls, QString ticket);
  enum class Delivery { Review, Drop, Folder, Finder };
  bool inspect(QList<QUrl> urls, QString app = {}, QString pinnedDevice = {},
               Delivery delivery = Delivery::Review);
  void receiveFiles(QList<QUrl> urls);
  bool offerShortcut(QVariantMap shortcut, QList<QUrl> urls, bool explicitOpen = false);
  bool canSwitchForReview(const QString &device) const;
  Q_INVOKABLE bool connectForReview(QString ticket, QString target = {});
  void cancelOpening(bool showFailure = false);
  bool requestingFiles() const { return readiness.isActive(); }
  Q_INVOKABLE bool accept(QString token, QString mode, QString app,
                          bool remember, bool recursive);
  Q_INVOKABLE void dismiss();
  Q_INVOKABLE bool saveToWindows(QString path, QString remote);
  Q_INVOKABLE bool retrieve(QString key);
  Q_INVOKABLE bool showApplication(QString key);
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
  bool policyAvailable{};
  QTimer cleanup, returnQueue;
  void automaticReturns();
  bool applyRule(QString oldExt, QString ext, const QVariantMap &rule, bool link);
  QString shortcutFor(const QString &digest) const;
  bool linked(const QString &ext, const QString &handler) const;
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
        proposed, result, pendingDefault;
    std::shared_ptr<ZpFiles> grant;
    uint64_t job{}, op{}, epoch{};
    uint32_t inputVersion{};
    qint64 viewerGeneration{};
    int error{};
    bool folder{}, direct{}, transferView{};
    bool autoReturn{}, ready{}, returning{};
    quint64 watch{};
  };
  bool canReturn(const Document &doc) const;
  bool sameView(const Document &doc) const;
  struct Pick {
    QString path, name, parent;
    bool folder{};
  };
  QList<Document> docs;
  void rememberEdits(TransferCenter::Interrupted &snapshot) const;
  int offerEdits(TransferCenter::Interrupted &snapshot);
  QList<Pick> choices;
  QList<QUrl> opening;
  // Finder launch requests never authorize data access. This short-lived
  // batch holds only URLs until both a connection and a review are requested.
  struct FinderRequest {
    QString key, device, handler;
    QList<QUrl> urls;
    QDeadlineTimer expiry;
    bool connected{};
    QString extension;
    bool explicitOpen{};
  };
  bool offerPreference(const QList<QUrl> &urls);
  QVariantList preferredTargets(const QString &extension, const QString &chosen = {}) const;
  FinderRequest proposedLaunch, pendingLaunch;
  QTimer readiness;
  void matchLaunch();
  QVariantMap review;
  QString setting;
  bool canOpen(QString app, bool solution = false) const;
  Document *find(QString key);
  void open(Document &item);
  void rememberDefault(Document &item);
  void report(QString code);
};
