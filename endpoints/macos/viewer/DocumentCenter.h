#pragma once
#include "exchange.h"
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QUrl>
#include <QVariantMap>
class Viewer;
class DocumentCenter final : public QObject {
  Q_OBJECT
  Q_PROPERTY(QVariantMap offer READ offer NOTIFY offerChanged)
  Q_PROPERTY(QVariantList items READ items NOTIFY changed)
public:
  explicit DocumentCenter(Viewer &owner);
  QVariantMap offer() const { return review; }
  QVariantList items() const;
  Q_INVOKABLE bool preview(QList<QUrl> urls);
  bool inspect(QList<QUrl> urls, QString app = {}, QString pinnedDevice = {});
  void receiveFiles(QList<QUrl> urls);
  Q_INVOKABLE bool accept(QString token, QString mode, QString app,
                          bool remember, bool recursive);
  Q_INVOKABLE void dismiss();
  Q_INVOKABLE bool retrieve(QString key);
  Q_INVOKABLE bool publish(QString key, QString digest);
  Q_INVOKABLE bool remove(QString key);
  Q_INVOKABLE bool reveal(QString key);
  void reset();
  void finish(const zeph::FileResult &result);
  void reply(const QJsonObject &ack);
  bool supportsOpen{};
signals:
  void offerChanged();
  void presented();
  void changed();
  void showDocuments();

private:
  Viewer &v;
  struct Document {
    QString id, local, remote, mode, original, state, app, opening, incoming,
        proposed, result;
    std::shared_ptr<ZpFiles> grant;
    uint64_t job{}, op{}, epoch{};
    uint32_t inputVersion{};
    qint64 viewerGeneration{};
    int error{};
    bool folder{};
  };
  struct Pick {
    QString path, name, parent;
    bool folder{};
  };
  QList<Document> docs;
  QList<Pick> choices;
  QList<QUrl> opening;
  QVariantMap review;
  QString setting;
  bool canOpen(QString app) const;
  Document *find(QString key);
  void open(Document &item);
  void report(QString code);
};
