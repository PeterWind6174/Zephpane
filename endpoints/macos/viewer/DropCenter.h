#pragma once
#include "FinderDrag.h"
#include "clipboard.h"
#include <QDeadlineTimer>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QVariantMap>
class QMimeData;
class QWindow;
class Viewer;

class DropCenter final : public QObject {
  Q_OBJECT
  Q_PROPERTY(QVariantMap offer READ offer NOTIFY changed)
  Q_PROPERTY(QVariantList receipts READ receipts NOTIFY receiptsChanged)
  Q_PROPERTY(bool hovering READ hovering NOTIFY hoverChanged)
  friend class ViewerTests;

public:
  explicit DropCenter(Viewer &viewer);
  ~DropCenter() override;
  void attach(QWindow *window);
  QVariantList receipts() const { return recent; }
  void receipt(int source, bool toMac, const QString &status,
               const QString &destination = {}, int count = 0, quint64 bytes = 0);
  Q_INVOKABLE void clearReceipts();
  QVariantMap offer() const { return preview; }
  bool hovering() const { return hover; }
  unsigned formats() const;
  QJsonObject pasteStatus() const;
  QJsonObject explorerOffer(const QJsonObject &message);
  void exportRequest(const QString &app, const QJsonObject &message, bool fresh);
  bool fromSurface(const QJsonObject &payload, const QString &app);
  Q_INVOKABLE void dismiss();
  Q_INVOKABLE bool submit(QString ticket);
  Q_INVOKABLE bool chooseDocuments();
  Q_INVOKABLE bool revealFile(QString item);
  Q_INVOKABLE bool reviewFile(QString item);
  Q_INVOKABLE bool dragFiles(QStringList items);
  Q_INVOKABLE bool dragRemoteFiles(QStringList items);
  Q_INVOKABLE bool dragReceived();
  Q_INVOKABLE QVariantMap previewReceived(const QString &receipt) const;
signals:
  void changed();
  void hoverChanged();
  void receiptsChanged();
  void showClipboard();

private:
  Viewer &v;
  QPointer<QWindow> window;
  QVariantList recent;
  QVariantMap preview;
  zeph::Clip item;
  uint64_t session{};
  uint32_t input{}, permission{}, announced{};
  QJsonObject lastPaste;
  QDeadlineTimer expiry;
  bool hover = false;
  zeph::finder::Session fileSession;
  uint64_t fileEpoch{};
  struct Pending {
    QString name;
    bool folder{};
    zeph::finder::Staging root;
    zeph::finder::Ready ready;
    QString token;
  };
  QHash<quint64, Pending> downloads;
  void cancelDownloads();
  QList<zeph::finder::Promise> remoteFiles(QStringList items);
  struct Export {
    int source;
    QString app;
    uint64_t epoch;
    qint64 generation;
    uint32_t input;
    QVariantMap item;
    QDeadlineTimer expiry;
    bool claimed;
    zeph::finder::Staging root;
    quint64 bytes{};
  };
  QHash<QString, Export> exports;
  bool canExport(int id, const QString &app) const;
  void resolveExport(const QString &app, int id, const QString &token, zeph::finder::Ready reply);
  void stageFile(QVariantMap row, zeph::finder::Ready ready,
                 const QString &token, bool explorer = false);
  bool eventFilter(QObject *watched, QEvent *event) override;
  bool review(zeph::Clip data, QString app);
  bool active() const;
  bool fileActive() const;
  bool valid() const;
  void refresh();
  std::unique_ptr<QMimeData> files(QStringList items) const;
  std::unique_ptr<QMimeData> received() const;
  bool sendToSystem(std::unique_ptr<QMimeData> data);
};
